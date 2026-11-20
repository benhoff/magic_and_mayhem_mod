#!/usr/bin/env python3
"""Exercise player defaults and real Qt startup with a disposable fake game launcher."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from coverage_claims import behavior_contract, required_sources, scenario_contract
from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', type=Path, required=True)
    parser.add_argument('--report', required=True)
    args = parser.parse_args()
    binary = args.binary.resolve()
    register = json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    behavior = next(b for b in register['behaviors'] if b['id']=='NP.native-player-autostart')
    scenario = next(s for s in register['scenarios'] if s['id']=='player.autostart-controls')
    sources = {name: hashlib.sha256((ROOT/name).read_bytes()).hexdigest()
               for name in sorted(required_sources(behavior))}
    report = dict(schema=1, success=False, original_game_executed=False, sources=sources,
                  binary_sha256=hashlib.sha256(binary.read_bytes()).hexdigest(), cases=[],
                  claims=[dict(behavior=behavior['id'], contract_sha256=behavior_contract(behavior, {}),
                               scenarios={scenario['id']:scenario_contract(scenario)})])
    try:
        controls = subprocess.run([sys.executable, '-B', str(ROOT/'tests/test-native-player-launcher.py')],
                                  capture_output=True, text=True, timeout=30)
        report['player_controls'] = dict(exit=controls.returncode, stdout=controls.stdout, stderr=controls.stderr)
        assert controls.returncode == 0, 'Player controls failed'
        # Run under a private X11 server, e.g. xvfb-run -a python3 -B this-tool ...
        for name, value, options, expected in (
                ('automatic', '1', [], 1), ('manual-override', '0', [], 0),
                ('direct-shell', None, [], 0), ('smoke-is-inert', '1', ['--smoke-test'], 0)):
            with tempfile.TemporaryDirectory(prefix='mnm-autostart-') as temporary:
                root = Path(temporary); (root/'tools').mkdir()
                marker = root/'calls'
                launcher = root/'tools/run-game.sh'
                launcher.write_text('#!/bin/sh\nprintf "%s\\n" "$*" >> "'+str(marker)+'"\n')
                launcher.chmod(0o755)
                env = dict(os.environ, QT_QPA_PLATFORM='xcb')
                env.pop('MNM_AUTO_LAUNCH', None)
                if value is not None:
                    env['MNM_AUTO_LAUNCH'] = value
                command = [str(binary), '--repo', str(root), '--renderer', 'native', *options]
                child = subprocess.Popen(command, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
                try:
                    deadline = time.monotonic() + (5 if expected else 1)
                    while child.poll() is None and time.monotonic() < deadline:
                        if expected and marker.exists():
                            time.sleep(.3)  # A second event-loop turn must not launch again.
                            break
                        time.sleep(.02)
                    observed_exit = child.poll()
                finally:
                    if child.poll() is None:
                        child.terminate()
                    try:
                        stdout, stderr = child.communicate(timeout=5)
                    except subprocess.TimeoutExpired:
                        child.kill(); stdout, stderr = child.communicate()
                calls = marker.read_text().splitlines() if marker.exists() else []
                report['cases'].append(dict(name=name, calls=calls, expected=expected,
                                            stdout=stdout, stderr=stderr, exit=child.returncode))
                if '--smoke-test' in options:
                    assert observed_exit == 0, 'Smoke test did not close normally'
                else:
                    assert observed_exit is None, 'Shell exited unexpectedly'
                assert len(calls) == expected, name+': incorrect launch count'
                if calls:
                    assert calls[0].startswith('launch --no-gamescope --window-size 800x600 --prefix ')
        report['success'] = True
    except Exception as error:
        report['error'] = repr(error)
    finally:
        report['sources_stable'] = all(hashlib.sha256((ROOT/n).read_bytes()).hexdigest()==h
                                       for n,h in sources.items())
        report['success'] &= report['sources_stable']
        write_report(ROOT, args.report, (json.dumps(report, indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'], cases=len(report['cases']), report=args.report)))
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
