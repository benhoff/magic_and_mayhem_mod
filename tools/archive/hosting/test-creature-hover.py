#!/usr/bin/env python3
"""Bounded synthetic hit-channel and delayed-title controls; no game launch."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import platform
import shlex
import subprocess
import time
from coverage_claims import behavior_contract, required_sources, scenario_contract
from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    if out.exists() or 'working' not in out.parts or (ROOT/args.report).exists():
        parser.error('Fresh owned working output and report paths required')
    out.mkdir(parents=True)
    register = json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    behavior = next(b for b in register['behaviors'] if b['id'] == 'HOST.creature-hover-title')
    scenario = next(s for s in register['scenarios'] if s['id'] == 'hosting.creature-hover-title')
    paths = required_sources(behavior)

    def sources():
        return {p: hashlib.sha256((ROOT/p).read_bytes()).hexdigest() for p in sorted(paths)}

    before = sources()
    report = dict(schema=1, success=False, source_sha256=before, runs=[],
                  scope=scenario['scope'], original_game_executed=False,
                  claims=[dict(behavior=behavior['id'], contract_sha256=behavior_contract(behavior, {}),
                               scenarios={scenario['id']: scenario_contract(scenario)})])

    def run(command, timeout=180):
        command = list(map(str, command))
        result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=timeout)
        report['runs'].append(dict(command=command, returncode=result.returncode, stdout=result.stdout, stderr=result.stderr))
        result.check_returncode()
        return result

    try:
        build = args.build.resolve()
        run(['cmake', '--build', build, '--target', 'mnm-qt-shell', 'viewport-presentation-test', '-j', '3'])
        run(['ctest', '--test-dir', build, '-R', '^qt-viewport-presentation(-hidpi)?$', '--output-on-failure'])
        spec = importlib.util.spec_from_file_location('hover_menu_build', ROOT/'tools/build-menu-observer.py')
        builder = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(builder)
        dll = builder.build(out/'pe32')
        binary = out/'observation-test'
        run(['clang', '--target=i386-linux-gnu', '-O1', '-std=c11', '-ffreestanding', '-fno-builtin',
             '-fno-stack-protector', '-fdeclspec', '-Wall', '-Wextra', '-Werror', '-Wno-ignored-attributes',
             '-Wno-unused-function', '-fno-pie', '-ffunction-sections', '-nostdlib', '-static', '-fuse-ld=lld',
             '-Wl,-e,_start,--image-base=0x10000000,--gc-sections',
             ROOT/'tests/creature-hover-observation-test.c', '-o', binary])
        command = [str(binary)]
        if platform.machine() == 'aarch64':
            log = out/'observation.log'
            done = out/'observation.exit'
            script = out/'observation.sh'
            script.write_text('exec > '+shlex.quote(str(log))+' 2>&1\n'+
                              shlex.join(['FEXInterpreter', str(binary)])+'\n'+
                              'result=$?\nprintf "%s\\n" "$result" > '+shlex.quote(str(done))+'\nexit "$result"\n')
            run(['muvm', '--', '/bin/bash', script])
            deadline = time.monotonic()+60
            while not done.exists() and time.monotonic()<deadline:
                time.sleep(0.1)
            if not done.exists() or done.read_text().strip() != '0':
                raise ValueError('i386 observation failed: '+(log.read_text() if log.exists() else 'no completion'))
            report['observation'] = json.loads(log.read_text())
        else:
            report['observation'] = json.loads(run(command).stdout)
        report['ctest_log'] = (build/'Testing/Temporary/LastTest.log').read_text()
        artifacts = [build/'mnm-qt-shell', build/'viewport-presentation-test', dll, binary]
        report['artifacts'] = {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in artifacts}
        report['source_stable'] = sources() == before
        report['success'] = report['source_stable'] and report['observation']['success']
    except (AssertionError, OSError, ValueError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
    digest = write_report(ROOT, args.report, (json.dumps(report, indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'], report=args.report, sha256=digest)))
    if not report['success']:
        raise SystemExit(1)


if __name__ == '__main__':
    main()
