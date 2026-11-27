#!/usr/bin/env python3
"""Compare the live selector body with the pinned No-CD selector on i386."""
import argparse
import hashlib
import json
import platform
from pathlib import Path
import shlex
import subprocess

from coverage_claims import behavior_contract, required_sources
from coverage_evidence import write_report
from original_x86 import PE32
from rts_controls_launch import HASH

ROOT = Path(__file__).resolve().parents[1]
BEHAVIOR = 'AI.live-enemy-task-selection'
RANGES = (
    (0x407920, 0x407982),   # Source traversal begin
    (0x407990, 0x407a73),   # Child and actor traversal
    (0x407b10, 0x407b8d),   # Source rewind
    (0x4284e0, 0x4289d7),   # Selector
    (0x54e200, 0x54e22b),   # Strategic RNG
    (0x5c5380, 0x5c53a8),   # Selector constants
    (0x5eb940, 0x5ebd28),   # RNG successor table
)


def sha(path):
    with path.open('rb') as source:
        return hashlib.file_digest(source, 'sha256').hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--original-root', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--report', required=True, type=Path)
    args = parser.parse_args()
    out = args.output.resolve()
    if out.exists() or not out.is_relative_to(ROOT / 'working') or (ROOT / args.report).exists():
        parser.error('Use fresh owned output and report paths')
    register = json.loads((ROOT / 'research/runtime/coverage/register.json').read_bytes())
    behavior = next((b for b in register['behaviors'] if b['id'] == BEHAVIOR), None)
    if behavior is None:
        parser.error('Register the selector contract before comparison')
    paths = required_sources(behavior)
    hashes = {path: sha(ROOT / path) for path in sorted(paths)}
    claims = [dict(behavior=BEHAVIOR, contract_sha256=behavior_contract(
        behavior, {b['id']: b for b in register['builds']}), scenarios={})]
    out.mkdir()
    report = dict(success=False, claims=claims, sources=hashes, original_sha256=HASH,
                  original_ranges=[], commands=[],
                  scope='Isolated i386 original and replacement selector comparison with supplied evaluator callbacks')

    def run(label, command):
        command = [str(arg) for arg in command]
        report['commands'].append(command)
        result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=150)
        (out / (label + '.log')).write_text(result.stdout + result.stderr)
        if result.returncode:
            raise ValueError(label + ' failed: ' + (result.stdout + result.stderr)[-2000:])
        return result.stdout

    manifest = args.original_root.resolve() / 'tools/original-manifest.sh'
    executable = manifest.parents[1] / 'original/Arcane_Nocd/Chaos.exe'
    try:
        run('original-before', [manifest, 'verify'])
        image = PE32(executable.read_bytes())
        if image.sha256 != HASH:
            raise ValueError('Unsupported original image')
        declarations, entries = [], []
        for index, (start, end) in enumerate(RANGES):
            raw = image.read(start, end - start)
            declarations.append(f'static const unsigned char part_{index}[] = {{' +
                                ','.join(map(str, raw)) + '};')
            entries.append(f'{{{start},{len(raw)},part_{index}}}')
            report['original_ranges'].append(dict(start=start, end=end, sha256=hashlib.sha256(raw).hexdigest()))
        declarations.append('static const struct {unsigned address, size; const unsigned char* bytes;} '
                            'original_parts[] = {' + ','.join(entries) + '};')
        (out / 'owner-task-original-image.h').write_text('\n'.join(declarations) + '\n')
        binary = out / 'selector'
        run('compiler', ['clang', '--version'])
        run('build', ['clang', '--target=i386-linux-gnu', '-std=c11', '-O2', '-Wall', '-Wextra',
                      '-Werror', '-Wno-unused-function', '-mno-sse', '-mno-mmx', '-ffreestanding',
                      '-fno-builtin', '-fno-stack-protector', '-fno-pie', '-nostdlib', '-static',
                      '-fuse-ld=lld', '-Wl,-e,_start,--image-base=0x10000000', '-I', out,
                      'tests/enemy-task-selection-test.c', '-o', binary])
        report['binary_sha256'] = sha(binary)
        if platform.machine() == 'aarch64':
            guest_log = out / 'guest.log'
            script = out / 'guest.sh'
            script.write_text('exec > ' + shlex.quote(str(guest_log)) + ' 2>&1\nexec ' +
                              shlex.join(['FEXInterpreter', str(binary)]) + '\n')
            run('execute', ['muvm', '--', '/bin/sh', script])
            result = guest_log.read_text()
        else:
            result = run('execute', [binary])
        report['comparison'] = json.loads(result)
        report['success'] = True
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
    finally:
        try:
            run('original-after', [manifest, 'verify'])
            report['original_unchanged'] = sha(executable) == HASH
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            report['original_unchanged'] = False
            report['original_error'] = str(error)
        report['sources_stable'] = all(sha(ROOT / path) == digest for path, digest in hashes.items())
        report['success'] &= report['original_unchanged'] and report['sources_stable']
        write_report(ROOT, args.report, (json.dumps(report, indent=2) + '\n').encode())
    print(json.dumps({k: report[k] for k in ('success', 'comparison', 'error') if k in report}))
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
