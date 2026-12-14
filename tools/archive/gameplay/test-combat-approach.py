#!/usr/bin/env python3
"""Build and retain bounded offline combat-approach policy execution."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import shlex

from coverage_claims import behavior_contract, required_sources, scenario_contract
from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]
BEHAVIOR = 'NP.combat-approach-intent'
SCENARIO = 'combat.stationary-approach-intent'


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    report_path = (ROOT / args.report).resolve()
    if out.exists() or not out.is_relative_to(ROOT / 'working'):
        parser.error('Require fresh owned working output')
    if report_path.exists() or not report_path.is_relative_to(ROOT / 'research/runtime'):
        parser.error('Require fresh research/runtime report')
    register = json.loads((ROOT / 'research/runtime/coverage/register.json').read_bytes())
    behavior = next(b for b in register['behaviors'] if b['id'] == BEHAVIOR)
    scenario = next(s for s in register['scenarios'] if s['id'] == SCENARIO)
    sources = {p: sha(ROOT / p) for p in sorted(required_sources(behavior))}
    compiler = Path(shutil.which('clang++'))
    result = dict(schema=1, success=False, sources=sources, commands=[],
                  claims=[dict(behavior=BEHAVIOR,
                               contract_sha256=behavior_contract(behavior, {b['id']: b for b in register['builds']}),
                               scenarios={SCENARIO: scenario_contract(scenario)})],
                  compiler=dict(path=str(compiler), sha256=sha(compiler)),
                  scope='Offline persistent stationary same-layer attack intent, bounded complete/blocked/pending route certificates. '
                        'Whole-footprint authored toroidal graph, closed/open gates, contention, invalidation and atomic failures. '
                        'No original execution/comparison, live hooks, travel, damage or timing claim.',
                  live_playtest=False, original_game_executed=False)
    out.mkdir(parents=True)

    def run(label, command, env=None):
        completed = subprocess.run(list(map(str, command)), cwd=ROOT, env=env,
                                   capture_output=True, timeout=180)
        data = completed.stdout + completed.stderr
        (out / (label + '.log')).write_bytes(data)
        result['commands'].append(dict(label=label, command=list(map(str, command)), returncode=completed.returncode))
        if completed.returncode:
            raise ValueError(label + ' failed: ' + data.decode(errors='replace')[-6000:])
        return completed.stdout

    try:
        result['compiler']['version'] = run('compiler', [compiler, '--version']).decode()
        for label, flags in [('normal', '-O2'), ('sanitized', '-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer')]:
            build = out / label
            run(label + '-configure', ['cmake', '-S', ROOT / 'game/combat-approach', '-B', build,
                                      '-DCMAKE_CXX_COMPILER=' + str(compiler), '-DCMAKE_BUILD_TYPE=Release',
                                      '-DCMAKE_CXX_FLAGS=' + flags])
            run(label + '-build', ['cmake', '--build', build, '--parallel', '2'])
            compiled = {}
            for depfile in build.rglob('*.o.d'):
                for word in shlex.split(depfile.read_text().replace(chr(92)+chr(10), ' ')):
                    path = Path(word)
                    path = (path if path.is_absolute() else depfile.parent/path).resolve()
                    if path.is_file() and path.is_relative_to(ROOT) and not path.is_relative_to(ROOT/'working'):
                        compiled[path.relative_to(ROOT).as_posix()] = sha(path)
            if not compiled or any(sources.get(n) != h for n, h in compiled.items()):
                raise ValueError('Undeclared compiled combat approach dependency')
            result[label + '_compiled_sources'] = compiled
            env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:halt_on_error=1', UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
            run(label + '-ctest', ['ctest', '--test-dir', build, '--output-on-failure'], env)
            result[label] = json.loads(run(label + '-fixtures', [build / 'combat-approach-test'], env))
            if not result[label]['success'] or result[label]['checks'] < 1:
                raise ValueError('No successful fixture execution')
        if result['normal'] != result['sanitized']:
            raise ValueError('Normal and sanitized fixture results differ')
        result['success'] = True
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        result['error'] = str(error)
    finally:
        result['sources_stable'] = all(sha(ROOT / p) == digest for p, digest in sources.items())
        result['success'] &= result['sources_stable']
        result['artifacts'] = {}
        paths = sorted(out.glob('*.log')) + [out / n / 'combat-approach-test' for n in ('normal', 'sanitized')]
        for path in paths:
            if not path.is_file():
                continue
            relative = path.relative_to(out).as_posix()
            name = report_path.relative_to(ROOT).as_posix().removesuffix('.json') + '-artifact-' + relative.replace('/', '-') + '.bin'
            payload = path.read_bytes()
            digest = write_report(ROOT, name, payload)
            result['artifacts'][relative] = dict(record=name, sha256=digest, bytes=len(payload))
        write_report(ROOT, report_path, (json.dumps(result, indent=2) + '\n').encode())
    print(json.dumps({k: result.get(k) for k in ('success', 'error', 'normal', 'sanitized', 'sources_stable')}))
    return not result['success']


if __name__ == '__main__':
    raise SystemExit(main())
