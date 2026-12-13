#!/usr/bin/env python3
"""Run the pinned direct and grouped comparisons and replay each step on the host."""
import argparse
import hashlib
import json
from pathlib import Path
import runpy
import shlex
import subprocess

from coverage_claims import behavior_contract, required_sources
from coverage_evidence import write_report
from original_x86 import PE32
from rts_controls_launch import HASH

ROOT = Path(__file__).resolve().parents[1]
BEHAVIOR = 'AI.host-owner-selector'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--original-root', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    path = (ROOT / args.report).resolve()
    if (out.exists() or not out.is_relative_to(ROOT / 'working') or path.exists()
            or not path.is_relative_to(ROOT / 'research/runtime')):
        parser.error('Use a fresh working directory and research/runtime report')
    register = json.loads((ROOT / 'research/runtime/coverage/register.json').read_bytes())
    row = next(b for b in register['behaviors'] if b['id'] == BEHAVIOR)
    contract = behavior_contract(row, {b['id']: b for b in register['builds']})

    def sources():
        return {p: hashlib.sha256((ROOT/p).read_bytes()).hexdigest() for p in sorted(required_sources(row))}

    report = dict(success=False, scope='Isolated original i386 fixture plus native replay of PE32 decisions and synthetic worker controls',
                  sources=sources(), claims=[dict(behavior=BEHAVIOR, contract_sha256=contract, scenarios={})],
                  commands=[], original_sha256=HASH)
    out.mkdir()

    def run(*args, data=None):
        command = list(map(str, args))
        report['commands'].append(command)
        return subprocess.run(command, input=data, cwd=ROOT, stdout=subprocess.PIPE,
                              timeout=180, check=True).stdout

    manifest = args.original_root.resolve() / 'tools/original-manifest.sh'
    original = manifest.parents[1] / 'original/Arcane_Nocd/Chaos.exe'
    try:
        run(manifest, 'verify')
        image = PE32(original.read_bytes())
        if image.sha256 != HASH:
            raise ValueError('Unrecognized No-CD source')
        sections = ','.join('{' + f"{s['address']},{s['offset']},{s['stored']}" + '}'
                            for s in image.sections if s['stored'])
        (out / 'original.S').write_text('.section .rodata\n.global original_bytes\noriginal_bytes:\n.incbin '
                                        + json.dumps(str(original)) + '\n')
        (out / 'hostile-original-image.h').write_text(
            f'#define ORIGINAL_BASE {image.base}\n#define ORIGINAL_LENGTH {image.length}\n'
            'extern const unsigned char original_bytes[];\n'
            'static const struct {unsigned address, offset, size;} original_sections[] = {'
            + sections + '};\n')
        ranges = runpy.run_path(str(ROOT / 'tools/test-enemy-task-selection.py'))['RANGES']
        parts = []
        for start, end in ranges:
            section = next(s for s in image.sections if s['address'] <= start
                           and end <= s['address'] + s['stored'])
            offset = start - section['address'] + section['offset']
            parts.append('{' + f'{start},{end-start},original_bytes+{offset}' + '}')
        (out / 'owner-task-original-image.h').write_text(
            'extern const unsigned char original_bytes[];\n'
            'static const struct {unsigned address, size; const unsigned char* bytes;} original_parts[] = {'
            + ','.join(parts) + '};\n')
        run('clang++', '-O2', '-std=c++17', '-Wall', '-Wextra', '-Werror',
            'tests/owner-selector-replay.cpp', '-o', out/'replay')
        for name, source in [('direct', 'enemy-task-selection'), ('grouped', 'hostile-grouped-selector-pe32')]:
            binary = out / name
            run('clang', '--target=i386-linux-gnu', '-std=c11', '-O2', '-Wall', '-Wextra',
                '-Werror', '-Wno-unused-function', '-mno-sse', '-mno-mmx', '-ffreestanding',
                '-fno-builtin', '-fno-stack-protector', '-fno-pie', '-nostdlib', '-static',
                '-fuse-ld=lld', '-Wl,-e,_start,--image-base=0x10000000', '-I', out,
                '-include', 'tests/owner-selector-trace.h', f'tests/{source}-test.c',
                out/'original.S', '-o', binary)
            trace = out / (name + '.trace')
            script = out / (name + '.sh')
            script.write_text('exec ' + shlex.join(['FEXInterpreter', str(binary)])
                              + ' > ' + shlex.quote(str(trace)) + '\n')
            run('muvm', '--', '/bin/sh', script)
            data = trace.read_bytes()
            split = data.rindex(b'{"cases":')
            if split % 100:
                raise ValueError('Partial selector trace')
            report[name] = dict(original=json.loads(data[split:]), trace_sha256=hashlib.sha256(data).hexdigest(),
                                host=json.loads(run(out/'replay', data=data[:split])))
            result = report[name]
            if result['original']['cases'] != (4096 if name == 'direct' else 2048):
                raise ValueError('Incomplete selector comparison')
            if result['host']['matched'] + result['host']['refused'] != split // 100:
                raise ValueError('Missing selector transitions')
        run('python3', '-B', 'tests/test-owner-selector.py')
        report['controls'] = True
        report['success'] = True
    finally:
        run(manifest, 'verify')
        report['sources_stable'] = sources() == report['sources']
        report['success'] &= report['sources_stable']
        write_report(ROOT, path, (json.dumps(report, indent=2) + '\n').encode())
    print(json.dumps({k: report[k] for k in ('success', 'direct', 'grouped')}))
    return int(not report['success'])


if __name__ == '__main__':
    raise SystemExit(main())
