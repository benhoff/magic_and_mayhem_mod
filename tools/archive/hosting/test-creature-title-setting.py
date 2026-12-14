#!/usr/bin/env python3
"""Record focused host preference and viewport controls without a game run."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
from coverage_claims import behavior_contract, required_sources, scenario_contract
from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--report', required=True)
    args = parser.parse_args()
    if (ROOT/args.report).exists():
        parser.error('A fresh report path is required')
    register = json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    behavior = next(b for b in register['behaviors'] if b['id'] == 'HOST.creature-title-setting')
    scenario = next(s for s in register['scenarios'] if s['id'] == 'hosting.creature-title-setting')

    def sources():
        return {p: hashlib.sha256((ROOT/p).read_bytes()).hexdigest() for p in sorted(required_sources(behavior))}

    before = sources()
    report = dict(schema=1, success=False, scope=scenario['scope'], source_sha256=before,
                  original_game_executed=False, claims=[dict(behavior=behavior['id'],
                      contract_sha256=behavior_contract(behavior, {}),
                      scenarios={scenario['id']: scenario_contract(scenario)})])
    build = args.build.resolve()
    try:
        command = ['ctest', '--test-dir', str(build), '-R',
                   '^(qt-preferences|qt-menu-preferences-controller|qt-menu-campaign-preferences|qt-viewport-presentation(-hidpi)?)$', '--output-on-failure']
        result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=150)
        report.update(command=command, returncode=result.returncode, stdout=result.stdout, stderr=result.stderr,
                      ctest_log=(build/'Testing/Temporary/LastTest.log').read_text())
        result.check_returncode()
        report['source_stable'] = sources() == before
        report['artifacts'] = {str(build/name): hashlib.sha256((build/name).read_bytes()).hexdigest()
                               for name in ['mnm-qt-shell', 'preferences-test', 'menu-preferences-controller-test',
                                            'menu-campaign-preferences-test', 'viewport-presentation-test']}
        report['success'] = report['source_stable']
    except (OSError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
    digest = write_report(ROOT, args.report, (json.dumps(report, indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'], report=args.report, sha256=digest)))
    if not report['success']:
        raise SystemExit(1)


if __name__ == '__main__':
    main()
