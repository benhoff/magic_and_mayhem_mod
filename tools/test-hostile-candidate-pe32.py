#!/usr/bin/env python3
"""Compare guarded hostile PE32 stages with the pinned No-CD bodies."""
import argparse
import hashlib
import json
from pathlib import Path
import platform
import shlex
import subprocess

from coverage_claims import behavior_contract, required_sources
from coverage_evidence import write_report
from original_x86 import PE32
from rts_controls_launch import HASH

ROOT = Path(__file__).resolve().parents[1]
STAGES = {
    'kind13-candidate': ('AI.live-kind13-candidate',
                         'Isolated i386 kind 13 target selection, probes, feature order and candidate continuation through original 0x43b4c0'),
    'spell-readiness': ('AI.live-spell-readiness',
                        'Isolated i386 spell mana, ordered inventory, production and shared pool cursors through original 0x51e530'),
    'task-target-refresh': ('AI.live-task-target-refresh',
                            'Isolated i386 task-owned target resolution, source cursors and center through original 0x407c10'),
    'owner-scheduler': ('AI.live-owner-scheduler',
                        'Isolated i386 count-mode owner scheduling through both original brain families and their queue continuations'),
    'creature-memory': ('AI.live-creature-memory',
                        'Isolated i386 creature-memory cache, sightings and matching through the original owner update'),
    'task-retirement': ('AI.live-hostile-task-retirement',
                        'Isolated i386 task-map retirement with original progress, expiry dispatch and cleanup continuations'),
    'task-execution': ('AI.live-hostile-task-execution',
                       'Isolated i386 kind 6 active-body slot with original refresh, danger, traversal and distance, and supplied command endpoints'),
    'initial-groups': ('AI.live-hostile-initial-groups',
                       'Isolated i386 cache-miss root and singleton construction with original clone ownership'),
    'task-install': ('AI.live-hostile-task-install',
                     'Isolated i386 direct-root installation with original map and evaluator factories'),
    'target-probes': ('AI.live-hostile-target-probes',
                      'Isolated i386 kind 6 target and probe loop with original regional search'),
    'task-replacement': ('AI.live-hostile-task-replacement',
                         'Isolated i386 direct-root decision with original progress and power services'),
    'winner-save': ('AI.live-hostile-winner-save',
                     'Isolated i386 kind 6 winner-save vtable comparison with a supplied allocator'),
    'features': ('AI.live-hostile-features',
                 'Isolated i386 comparison of the 67-feature prefix with original iterator, allocation, danger, mana and income helpers and a supplied spell-wait endpoint'),
    'candidate': ('AI.live-hostile-candidate',
                  'Isolated i386 candidate completion and fallback with supplied inference and allocator'),
    'preparation': ('AI.live-hostile-preparation',
                    'Isolated i386 preparation and fallback with supplied special-cell, distress and memory group services'),
    'grouping': ('AI.live-hostile-grouping',
                 'Isolated i386 full builder and clone with guarded cache-miss merging, supplied allocator and reachability'),
}


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--original-root', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--report', required=True, type=Path)
    choice = parser.add_mutually_exclusive_group()
    choice.add_argument('--preparation', action='store_true',
                        help='Compare the kind 6 preparation slot instead of candidate completion')
    choice.add_argument('--grouping', action='store_true',
                        help='Compare the kind 6 hostile cache-miss grouping detour')
    choice.add_argument('--features', action='store_true',
                        help='Compare the hostile candidate model prefix')
    choice.add_argument('--winner-save', action='store_true',
                        help='Compare the kind 6 winner-save vtable slot')
    choice.add_argument('--task-replacement', action='store_true',
                        help='Compare the direct-root active-task replacement gate')
    choice.add_argument('--target-probes', action='store_true',
                        help='Compare kind 6 target enumeration and count-budgeted probes')
    choice.add_argument('--task-install', action='store_true',
                        help='Compare the direct-root chosen-task installer')
    choice.add_argument('--initial-groups', action='store_true',
                        help='Compare initial hostile-memory cache construction')
    choice.add_argument('--task-execution', action='store_true',
                        help='Compare ordinary-melee hostile active task execution')
    choice.add_argument('--task-retirement', action='store_true',
                        help='Compare the active task retirement decisions and cleanup dispatch')
    choice.add_argument('--creature-memory', action='store_true',
                        help='Compare both cache banks and the original mode 1/2 creature-memory lifecycle')
    choice.add_argument('--owner-scheduler', action='store_true',
                        help='Compare independent budgets, queues and resume order in the count-mode scheduler')
    choice.add_argument('--task-target-refresh', action='store_true',
                        help='Compare installed-task sighting resolution and centering')
    choice.add_argument('--spell-readiness', action='store_true',
                        help='Compare spell-mana readiness and actor-pool traversal')
    choice.add_argument('--kind13-candidate', action='store_true',
                        help='Compare kind 13 target selection, search budget and candidate assembly')
    args = parser.parse_args()
    stage = next((name for name in ('kind13-candidate', 'spell-readiness', 'task-target-refresh', 'owner-scheduler', 'creature-memory', 'task-retirement', 'task-execution', 'initial-groups', 'task-install', 'target-probes', 'task-replacement', 'winner-save', 'features', 'grouping', 'preparation') if getattr(args, name.replace('-', '_'))),
                 'candidate')
    behavior_id, scope = STAGES[stage]
    output = args.output.resolve()
    if (output.exists() or not output.is_relative_to(ROOT / 'working')
            or (ROOT / args.report).exists()):
        parser.error('Use fresh owned output and report paths')
    register = json.loads((ROOT / 'research/runtime/coverage/register.json').read_bytes())
    behavior = next(b for b in register['behaviors'] if b['id'] == behavior_id)
    sources = {path: digest(ROOT / path) for path in sorted(required_sources(behavior))}
    report = dict(success=False, sources=sources, original_sha256=HASH, commands=[],
                  claims=[dict(behavior=behavior_id, scenarios={}, contract_sha256=behavior_contract(
                      behavior, {b['id']: b for b in register['builds']}))],
                  scope=scope)
    output.mkdir()

    def run(label, command):
        command = [str(arg) for arg in command]
        report['commands'].append(command)
        result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=180)
        (output / (label + '.log')).write_text(result.stdout + result.stderr)
        if result.returncode:
            raise ValueError(label + ' failed: ' + (result.stdout + result.stderr)[-2000:])
        return result.stdout

    original_root = args.original_root.resolve()
    manifest = original_root / 'tools/original-manifest.sh'
    executable = original_root / 'original/Arcane_Nocd/Chaos.exe'
    try:
        run('original-before', [manifest, 'verify'])
        image = PE32(executable.read_bytes())
        if image.sha256 != HASH:
            raise ValueError('Unsupported original image')
        (output / 'original.S').write_text(
            '.section .rodata\n.global original_bytes\noriginal_bytes:\n.incbin '
            + json.dumps(str(executable)) + '\n')
        sections = ',\n'.join('{' + f"{s['address']},{s['offset']},{s['stored']}" + '}'
                              for s in image.sections if s['stored'])
        (output / 'hostile-original-image.h').write_text(
            f'#define ORIGINAL_BASE {image.base}\n#define ORIGINAL_LENGTH {image.length}\n'
            'extern const unsigned char original_bytes[];\n'
            'static const struct {unsigned address, offset, size;} original_sections[] = {\n'
            + sections + '\n};\n')
        binary = output / stage
        report['compiler'] = run('compiler', ['clang', '--version']).splitlines()[0]
        run('build', ['clang', '--target=i386-linux-gnu', '-std=c11', '-O2', '-Wall', '-Wextra',
                      '-Werror', '-Wno-unused-function', '-mno-sse', '-mno-mmx', '-ffreestanding',
                      '-fno-builtin', '-fno-stack-protector', '-fno-pie', '-nostdlib', '-static',
                      '-fuse-ld=lld', '-Wl,-e,_start,--image-base=0x10000000', '-I', output,
                      f'tests/hostile-{stage}-pe32-test.c', output / 'original.S', '-o', binary])
        report['binary_sha256'] = digest(binary)
        if platform.machine() == 'aarch64':
            log = output / 'guest.log'
            script = output / 'guest.sh'
            script.write_text('exec > ' + shlex.quote(str(log)) + ' 2>&1\nexec '
                              + shlex.join(['FEXInterpreter', str(binary)]) + '\n')
            try:
                run('execute', ['muvm', '--', '/bin/sh', script])
            except ValueError as error:
                if log.exists():
                    raise ValueError(str(error) + '\n' + log.read_text()[-2000:]) from error
                raise
            result = log.read_text()
        else:
            result = run('execute', [binary])
        report['comparison'] = json.loads(result)
        report['success'] = True
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
    finally:
        try:
            run('original-after', [manifest, 'verify'])
            report['original_unchanged'] = digest(executable) == HASH
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            report['original_unchanged'] = False
            report['original_error'] = str(error)
        report['sources_stable'] = all(digest(ROOT / path) == value for path, value in sources.items())
        report['success'] &= report['original_unchanged'] and report['sources_stable']
        write_report(ROOT, args.report, (json.dumps(report, indent=2) + '\n').encode())
    print(json.dumps({k: report[k] for k in ('success', 'comparison', 'error') if k in report}))
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
