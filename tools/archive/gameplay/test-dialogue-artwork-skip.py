#!/usr/bin/env python3
"""Bounded read-only speech observation and native in-art control tests, no game launch."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import platform
import shlex
import subprocess
import time
from coverage_claims import required_sources
from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--assets', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    if out.exists() or 'working' not in out.parts or (ROOT/args.report).exists():
        parser.error('Fresh owned working output and report paths required')
    out.mkdir(parents=True)
    register = json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    behavior = next(b for b in register['behaviors'] if b['id'] == 'NP.campaign-dialogue-skip')
    paths = required_sources(behavior)

    def sources():
        return {p: hashlib.sha256((ROOT/p).read_bytes()).hexdigest() for p in sorted(paths)}

    before = sources()
    report = dict(schema=1, success=False, source_sha256=before, runs=[],
                  original_game_executed=False,
                  scope='Synthetic read-only speech-card collector, guarded PE32 observer build, real Qt/X11 styled button placement on installed parchment/portrait artwork at both game resolutions and normal/fractional DPI; first-two-page/stale/unknown-art rejection, semantic click and no click forwarding. Existing F12 input controls. No live campaign/script/presentation equivalence or stage promotion.')

    def run(command, timeout=300, env=None):
        command = list(map(str, command))
        result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=timeout, env=env)
        report['runs'].append(dict(command=command, returncode=result.returncode, stdout=result.stdout, stderr=result.stderr))
        result.check_returncode()
        return result

    try:
        import os
        build = args.build.resolve()
        run(['cmake', '--build', build, '--target', 'mnm-qt-shell', 'dialogue-skip-overlay-test', 'qt-input-test', '-j', '4'], timeout=900)
        assets = args.assets.resolve()
        selected = [assets/'CFG/speechbox.cfg']
        for canvas in ['800x600', '640x480']:
            selected.extend(assets/f'SpeechBox/{canvas}/Speech{canvas}-{i}.JPG' for i in range(1, 7))
            selected.extend(p for p in (assets/f'Portraits/{canvas}').iterdir() if p.stem.lower() == f'hermes {canvas}')
        selected.extend(assets/p for p in ['Sprites/heading text 800.sft', 'Sprites/body text 800.sft', 'Sprites/Tooltip Text.sft', 'Sprites/yellowtext.sft'])
        report['asset_sha256'] = {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in selected}
        for scale in ['1', '1.5']:
            target = out/('dpi-'+scale)
            target.mkdir()
            env = dict(os.environ, QT_SCALE_FACTOR=scale, LIBGL_ALWAYS_SOFTWARE='1', QT_QPA_PLATFORM='xcb')
            run(['xvfb-run', '-a', '-s', '-screen 0 1920x1440x24', build/'dialogue-skip-overlay-test', assets, target], env=env)
        run(['ctest', '--test-dir', build, '-R', '^qt-shell-input', '--output-on-failure'])
        spec = importlib.util.spec_from_file_location('dialogue_card_menu_build', ROOT/'tools/build-menu-observer.py')
        builder = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(builder)
        dll = builder.build(out/'pe32')
        binary = out/'observation-test'
        run(['clang', '--target=i386-linux-gnu', '-O1', '-std=c11', '-ffreestanding', '-fno-builtin',
             '-fno-stack-protector', '-fdeclspec', '-Wall', '-Wextra', '-Werror', '-Wno-ignored-attributes',
             '-Wno-unused-function', '-fno-pie', '-ffunction-sections', '-nostdlib', '-static', '-fuse-ld=lld',
             '-Wl,-e,_start,--image-base=0x10000000,--gc-sections',
             ROOT/'tests/dialogue-card-observation-test.c', '-o', binary])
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
            report['observation'] = json.loads(run([binary]).stdout)
        report['ctest_log'] = (build/'Testing/Temporary/LastTest.log').read_text()
        artifacts = [build/'mnm-qt-shell', build/'dialogue-skip-overlay-test', build/'qt-input-test', dll, binary]
        artifacts.extend(out.glob('dpi-*/*.png'))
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
