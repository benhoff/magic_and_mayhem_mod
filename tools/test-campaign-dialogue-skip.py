#!/usr/bin/env python3
"""Build PE32 controls and execute pinned-original x86 speech completion."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import shlex
import subprocess
import tempfile
from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]
SOURCES = ['runtime/menu/dialogue_skip_policy.h', 'runtime/menu/dialogue_skip.h',
           'tests/dialogue-skip-policy-test.c', 'tests/dialogue-skip-reference.c', 'tests/dialogue-skip-linux-os.h',
           'tools/test-campaign-dialogue-skip.py', 'runtime/shadow/win32_min.h',
           'tools/export-menu-support.py', 'runtime/rts-controls/bridge.c',
           'tests/rts-controls-bridge-test.c', 'tests/rts-controls-freestanding32.h',
           'game/input/rts_controls.c', 'game/input/rts_controls.h',
           'tools/build-rts-controls.py', 'patches/rts-controls.json']


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--executable', type=Path, required=True)
    parser.add_argument('--report', required=True)
    parser.add_argument('--muvm', action='store_true')
    args = parser.parse_args()
    parent = ROOT/'working/tests/dialogue-skip'
    parent.mkdir(parents=True, exist_ok=True)
    out = Path(tempfile.mkdtemp(prefix='run-', dir=parent))
    print(out, flush=True)
    sources = {p: hashlib.sha256((ROOT/p).read_bytes()).hexdigest() for p in SOURCES}
    report = dict(schema=1, success=False, sources=sources, output=str(out),
                  scope='Native policy plus actual pinned original speech-dismissal and close bodies in a private x86 fixture using the original thiscall ABI. OS, script callback and allocation dependencies supplied. PE32 cross-build is separate. No live campaign/tutorial or complete script scheduling equivalence claim.')
    try:
        spec = importlib.util.spec_from_file_location('dialogue_pe', ROOT/'tools/export-menu-support.py')
        exporter = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(exporter)
        data = exporter.pinned_image(args.executable)
        report['original_sha256'] = hashlib.sha256(data).hexdigest()
        header = ''
        report['anchors'] = {}
        for name, start, end in [('key', 0x46c070, 0x46c078),
                                 ('advance', 0x574980, 0x5749b8),
                                 ('close', 0x574390, 0x57440a)]:
            at = exporter.image_offset(data, start, end-start)
            body = data[at:at+end-start]
            header += 'static const u8 '+name+'_original[]={' + ','.join(map(str, body)) + '};\n'
            report['anchors'][name] = dict(address=start, bytes=body.hex())
        (out/'dialogue-original.h').write_text(header)
        with (out/'checks.log').open('w') as log:
            subprocess.run(['clang', '-std=c11', '-Wall', '-Wextra', '-Werror', '-O2',
                            str(ROOT/'tests/dialogue-skip-policy-test.c'), '-o', str(out/'policy')],
                           stdout=log, stderr=subprocess.STDOUT, check=True)
            subprocess.run([str(out/'policy')], stdout=log, stderr=subprocess.STDOUT, check=True)
            imports = {'VirtualProtect': 16, 'GetLastError': 0, 'SetLastError': 4,
                       'GetTickCount': 0, 'ExitProcess': 4}
            (out/'kernel32.def').write_text('LIBRARY KERNEL32.dll\nEXPORTS\n'+
                                          ''.join(f'{name}@{size}\n' for name, size in imports.items()))
            subprocess.run(['llvm-dlltool', '-m', 'i386', '-D', 'KERNEL32.dll', '-d', str(out/'kernel32.def'),
                            '-l', str(out/'kernel32.lib'), '--kill-at'], stdout=log, stderr=subprocess.STDOUT, check=True)
            subprocess.run(['clang', '--target=i686-pc-windows-msvc', '-O2', '-ffreestanding', '-fno-builtin',
                            '-fno-stack-protector', '-mno-sse', '-mno-mmx', '-Wall', '-Wextra', '-Werror',
                            '-I', str(out), '-c', str(ROOT/'tests/dialogue-skip-reference.c'),
                            '-o', str(out/'fixture.obj')], stdout=log, stderr=subprocess.STDOUT, check=True)
            subprocess.run(['lld-link', '/machine:x86', '/entry:start', '/subsystem:console', '/base:0x400000',
                            '/dynamicbase:no', '/nodefaultlib', '/safeseh:no', '/timestamp:0',
                            f'/out:{out/"fixture.exe"}', str(out/'fixture.obj'), str(out/'kernel32.lib')],
                           stdout=log, stderr=subprocess.STDOUT, check=True)
            subprocess.run(['clang', '--target=i686-linux-gnu', '-O2', '-ffreestanding', '-fno-builtin',
                            '-fno-stack-protector', '-fno-pie', '-nostdlib', '-static', '-fuse-ld=lld',
                            '-Wl,-Ttext=0x1000000', '-Wl,-e,_start', '-DMNM_LINUX_REFERENCE',
                            '-Wall', '-Wextra', '-Werror', '-I', str(out),
                            str(ROOT/'tests/dialogue-skip-reference.c'), '-o', str(out/'reference')],
                           stdout=log, stderr=subprocess.STDOUT, check=True)
            execute = ['muvm', '-i', '--', 'FEXInterpreter', str(out/'reference')] if args.muvm else [str(out/'reference')]
            result = subprocess.run(execute, stdout=log, stderr=subprocess.STDOUT, timeout=30)
            report['exit_code'] = result.returncode
            report['execution_backend'] = 'x86 Linux, supplied OS, original thiscall bodies'
            if result.returncode:
                raise ValueError('x86 original reference exited '+str(result.returncode))
            rts_spec = importlib.util.spec_from_file_location('dialogue_rts_build', ROOT/'tools/build-rts-controls.py')
            rts_builder = importlib.util.module_from_spec(rts_spec)
            rts_spec.loader.exec_module(rts_builder)
            rts_builder.build(out/'rts')
            dependency = out/'rts-reference.d'
            extra_sources = [str(ROOT/path) for path in ('game/navigation/crowd_navigation.c','game/navigation/idle_yield.c') if (ROOT/path).exists()]
            subprocess.run(['clang', '--target=i686-linux-gnu', '-O2', '-ffreestanding', '-fno-builtin',
                            '-fno-stack-protector', '-fno-pie', '-nostdlib', '-static', '-fuse-ld=lld',
                            '-Wl,--image-base=0x1000000', '-Wl,-e,_start', '-DMNM_RTS_FREESTANDING32',
                            '-fdeclspec', '-Wno-ignored-attributes', '-Wall', '-Wextra', '-Werror',
                            '-I', str(out/'rts'), '-MD', '-MF', str(dependency),
                            str(ROOT/'tests/rts-controls-bridge-test.c'), str(ROOT/'game/input/rts_controls.c'),
                            *extra_sources,
                            '-o', str(out/'rts-reference')], stdout=log, stderr=subprocess.STDOUT, check=True)
            for name in shlex.split(dependency.read_text().replace('\\\n', '').split(':', 1)[1]):
                path = Path(name).resolve()
                if path.is_relative_to(ROOT) and not path.is_relative_to(ROOT/'working'):
                    report['sources'][path.relative_to(ROOT).as_posix()] = hashlib.sha256(path.read_bytes()).hexdigest()
            report['sources'].update(json.loads((out/'rts/manifest.json').read_text())['sources'])
            execute = [str(out/'rts-reference')]
            if args.muvm:
                execute = ['muvm', '-i', '--', '/bin/sh', '-c',
                           shlex.join(['FEXInterpreter', str(out/'rts-reference')])+' > '+shlex.quote(str(out/'rts.log'))+' 2>&1']
            with (out/'rts.log' if not args.muvm else out/'muvm.log').open('w') as trace:
                result = subprocess.run(execute, stdout=trace, stderr=subprocess.STDOUT, timeout=30)
            if result.returncode:
                raise ValueError('RTS compatibility reference exited '+str(result.returncode))
            report['rts_controls'] = json.loads((out/'rts.log').read_text())
            if not report['rts_controls']['success']:
                raise ValueError('RTS controls did not pass')
            report['rts_binary_sha256'] = hashlib.sha256((out/'rts-reference').read_bytes()).hexdigest()
        report['tested_binary_sha256'] = hashlib.sha256((out/'reference').read_bytes()).hexdigest()
        report['pe32_build_sha256'] = hashlib.sha256((out/'fixture.exe').read_bytes()).hexdigest()
        report['sources_unchanged'] = all(hashlib.sha256((ROOT/p).read_bytes()).hexdigest() == h for p, h in report['sources'].items())
        report['input_unchanged'] = exporter.pinned_image(args.executable) == data
        report['success'] = report['sources_unchanged'] and report['input_unchanged']
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
    digest = write_report(ROOT, args.report, (json.dumps(report, indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'], sha256=digest, error=report.get('error'))))
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
