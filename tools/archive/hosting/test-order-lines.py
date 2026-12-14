#!/usr/bin/env python3
"""Retain bounded selected-creature order observation/channel/UI checks; no original game launch."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import platform
import shlex
import subprocess
import time
from coverage_claims import behavior_contract, required_sources, scenario_contract
from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]
BEHAVIORS = ('HOST.creature-order-lines', 'HOST.creature-status-feedback')
SCENARIO = 'hosting.creature-order-lines'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, required=True)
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
    behaviors = [next(b for b in register['behaviors'] if b['id'] == bid) for bid in BEHAVIORS]
    scenario = next(s for s in register['scenarios'] if s['id'] == SCENARIO)
    sources = {p: hashlib.sha256((ROOT / p).read_bytes()).hexdigest() for p in sorted(set().union(*(required_sources(b) for b in behaviors)))}
    report = dict(schema=1, success=False, sources=sources, runs=[],
                  claims=[dict(behavior=b["id"], contract_sha256=behavior_contract(b, {}),
                               scenarios={SCENARIO: scenario_contract(scenario)}) for b in behaviors],
                  scope=scenario['scope'], original_game_executed=False, live_playtest=False)
    out.mkdir(parents=True)
    artifacts = []

    def run(label, command, environment=None):
        command = list(map(str, command))
        result = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True, timeout=240)
        data = result.stdout + result.stderr
        (out / (label + '.log')).write_bytes(data)
        report['runs'].append(dict(label=label, command=command, returncode=result.returncode))
        if result.returncode:
            raise ValueError(label + ' failed: ' + data.decode(errors='replace')[-5000:])
        return result.stdout.decode()

    def builder(name, script):
        spec = importlib.util.spec_from_file_location(name, ROOT / script)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        dll = module.build() if name == 'scene-pe32' else module.build(out / name)
        artifacts.extend([dll, dll.parent / 'manifest.json'])
        return dll

    try:
        build = args.build.resolve()
        run('native-build', ['cmake', '--build', build, '--target', 'mnm-qt-shell',
                            'order-lines-test', 'qt-input-test', 'native-render-worker-test', 'native-frame-export-retry-test', 'idle-creatures-test', 'menu-startup-resources-test', '-j', '3'])
        run('qt-tests', ['ctest', '--test-dir', build, '-R',
                        '^(order-lines|idle-creatures|qt-menu-startup-resources|qt-shell-input|qt-shell-input-hidpi)$', '--output-on-failure'], dict(os.environ,MNM_STATUS_PREVIEW=str(out/'retreat-selected.png')))
        env = dict(os.environ, QT_QPA_PLATFORM='xcb', LIBGL_ALWAYS_SOFTWARE='1', QT_SCALE_FACTOR='1.5')
        run('qt-hidpi', ['xvfb-run', '-a', build / 'order-lines-test'], env)
        env = dict(os.environ, QT_QPA_PLATFORM='xcb', LIBGL_ALWAYS_SOFTWARE='1')
        run('qt-raster', ['xvfb-run', '-a', build / 'order-lines-test'], dict(env, MNM_NATIVE_DEVICE_RECOVERY='1'))
        run('qt-raster-hidpi', ['xvfb-run', '-a', build / 'order-lines-test'], dict(env, MNM_NATIVE_DEVICE_RECOVERY='1', QT_SCALE_FACTOR='1.5'))
        run('worker-regression', ['xvfb-run', '-a', build / 'native-render-worker-test'], dict(env, MNM_NATIVE_FRAME_TRACE='1', MNM_WORKER_STATUS_CADENCE='1', GALLIUM_DRIVER='llvmpipe', LP_NUM_THREADS='4'))
        run('completed-export-retry', ['xvfb-run', '-a', build / 'native-frame-export-retry-test'], env)
        menu = builder('menu-pe32', 'tools/build-menu-observer.py')
        builder('scene-pe32', 'tools/build-scene-observer.py')
        exports = run('menu-exports', ['llvm-readobj', '--coff-exports', menu])
        if 'Name: MenuOrderLinesFrameV2\n' not in exports:
            raise ValueError('Missing undecorated frame-pairing peer export')
        for label, flags in [('normal', ['-O2']), ('sanitized', ['-O1', '-g', '-fsanitize=address,undefined'])]:
            peer = out / ('frame-peer-' + label)
            run('peer-build-' + label, ['clang', '-std=c11', '-Wall', '-Wextra', '-Werror', *flags,
                                      ROOT / 'tests/order-lines-frame-peer-test.c', '-o', peer])
            run('peer-' + label, [peer])
            artifacts.append(peer)
        binary = out / 'adapter-test'
        run('adapter-build', ['clang', '--target=i386-linux-gnu', '-DMNM_RTS_FREESTANDING32',
            '-O1', '-std=c11', '-ffreestanding', '-fno-builtin', '-fno-stack-protector', '-fdeclspec',
            '-Wall', '-Wextra', '-Werror', '-Wno-ignored-attributes', '-Wno-unused-function',
            '-fno-pie', '-nostdlib', '-static', '-fuse-ld=lld', '-Wl,-e,_start,--image-base=0x10000000',
            '-ffunction-sections', '-Wl,--gc-sections',
            ROOT / 'tests/order-lines-observation-test.c', '-o', binary])
        artifacts.append(binary)
        if platform.machine() == 'aarch64':
            log, done, script = out / 'adapter.log', out / 'adapter.exit', out / 'adapter.sh'
            script.write_text('exec > ' + shlex.quote(str(log)) + ' 2>&1\n' +
                shlex.join(['FEXInterpreter', str(binary)]) + '\nresult=$?\nprintf "%s\\n" "$result" > ' +
                shlex.quote(str(done)) + '\nexit "$result"\n')
            run('adapter-launch', ['muvm', '--', '/bin/bash', script])
            deadline = time.monotonic() + 60
            while not done.exists() and time.monotonic() < deadline:
                time.sleep(0.1)
            if not done.exists() or done.read_text().strip() != '0':
                raise ValueError('i386 fixture failed: ' + (log.read_text() if log.exists() else 'no completion'))
            text = log.read_text()
        else:
            text = run('adapter', [binary])
        report['adapter'] = [json.loads(line) for line in text.splitlines() if line.startswith('{')]
        if len(report['adapter']) != 1 or not all(row['success'] for row in report['adapter']):
            raise ValueError('Missing order observer fixture result')
        artifacts.extend(build / name for name in ['mnm-qt-shell', 'order-lines-test', 'qt-input-test', 'native-render-worker-test', 'native-frame-export-retry-test', 'idle-creatures-test', 'menu-startup-resources-test'])
        report['success'] = True
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
    finally:
        report['sources_stable'] = all(hashlib.sha256((ROOT / p).read_bytes()).hexdigest() == digest for p, digest in sources.items())
        report['success'] &= report['sources_stable']
        report['artifacts'] = {}
        for path in sorted(set(artifacts + list(out.glob('*.log')) + list(out.glob('*.png')))):
            if not path.is_file():
                continue
            payload = path.read_bytes()
            suffix = hashlib.sha256(str(path).encode()).hexdigest()[:16]
            name = report_path.relative_to(ROOT).as_posix().removesuffix('.json') + '-artifact-' + suffix + '.bin'
            digest = write_report(ROOT, name, payload)
            report['artifacts'][str(path)] = dict(record=name, sha256=digest, bytes=len(payload))
        write_report(ROOT, report_path, (json.dumps(report, indent=2) + '\n').encode())
    print(json.dumps({k: report.get(k) for k in ('success', 'error', 'adapter', 'sources_stable')}))
    return not report['success']


if __name__ == '__main__':
    raise SystemExit(main())
